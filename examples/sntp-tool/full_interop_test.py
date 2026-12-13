#!/usr/bin/env python3
"""The full NTP client and interleaved mode against chrony, in an unprivileged network
namespace (loopback). Neither touches the system clock: our client disciplines a software
clock over it (`sntp_tool sync`), chronyd runs with -x.

1. `server` (ctest ntp_full_interop_chrony_server): chronyd serves (local reference);
   `sntp_tool sync xleave` polls it and two of our servers: it must update its clock,
   stay within 2 ms of the system clock (all three serve it), and use interleaved
   replies (chrony answers interleaved requests).
2. `comparison` (ctest ntp_full_interop_chrony), on the same input: our server serves a
   time 0.25 s ahead and 30 ppm fast (`serve skew= ppm= xleave`). chronyd -x (`xleave`,
   logging its tracking) and our full client track it at the same time, for the same
   time, at the same poll (2 s). chronyd must end
   within 0.5 ppm of the 30 ppm (else the comparison is void: chronyd is the control, and
   on a loaded host it sometimes ends 1 to 2 ppm off; a void comparison is run again, up
   to ATTEMPTS times, and fails only if chronyd never converges), ours within 2 ppm and
   within 2 ms of the server's time. The settling times are printed, not asserted: our
   receive stamps are read in user space, late by the host's scheduling, chrony's in the
   kernel; ntp_full_test compares the algorithms at chrony's noise ("at poll 1 with
   chrony's noise"). The server must have answered chronyd in interleaved mode.

Usage: full_interop_test.py SNTP_TOOL server|comparison
"""
import calendar
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools',
                                'netns'))
import netns  # noqa: E402

CHRONYD = '/usr/sbin/chronyd'
SERVER_RUN = 15  # seconds our client runs in part 1 (about 20 updates at poll 1)
# Seconds both clients run in part 2, at the same time. On linux-gcc (2026-12-13, load 4
# to 10) chronyd settled within 1 ppm in 2 to 24 s, ours in 16 to 40 s: at 35 s ours
# ended 5.8 ppm off in one of seven runs (chronyd converged on the same input), at 55 s
# within 0.4 ppm in four of four. Ours needs this long; see phase 10's chrony item.
RUN = 50
ATTEMPTS = 3  # comparisons run when chronyd (the control) does not converge


class Void(Exception):
    """chronyd did not converge: the comparison says nothing about our client."""


def fail(msg):
    print('FAIL: ' + msg)
    sys.exit(1)


def start_server(tool, port, seconds, *extra):
    srv = subprocess.Popen([tool, 'serve', str(port), str(seconds), '127.0.0.1'] + list(extra),
                           stdout=subprocess.PIPE, text=True)
    if srv.stdout.readline().strip() != 'ready':
        fail('sntp_tool serve did not start')
    return srv


def finish_server(srv):
    out = srv.communicate(timeout=60)[0]
    m = re.search(r'replies (\d+) .* interleaved (\d+)', out)
    if not m:
        fail('server printed no counters: %r' % out)
    return int(m.group(1)), int(m.group(2))


def parse_sync(out):
    adjust = [(float(m.group(1)), float(m.group(2)), float(m.group(3)))
              for m in re.finditer(r'adjust t ([0-9.]+) offset (-?[0-9.e+-]+) frequency '
                                   r'(-?[0-9.e+-]+)', out)]
    m = re.search(r'final offset (-?[0-9.e+-]+) frequency (-?[0-9.e+-]+) updates (\d+) steps '
                  r'(\d+) peer (-?\d+) stratum (\d+) sent (\d+) received (\d+) interleaved (\d+)',
                  out)
    if not m:
        fail('sync printed no final state: %r' % out[-2000:])
    return adjust, {'offset': float(m.group(1)), 'frequency': float(m.group(2)),
                    'updates': int(m.group(3)), 'steps': int(m.group(4)),
                    'stratum': int(m.group(6)), 'interleaved': int(m.group(9))}


def settled(points, target, bound):
    """The first time from which |value - target| stays below bound (None if never)."""
    t_settle = None
    for t, v in points:
        if abs(v - target) >= bound:
            t_settle = None
        elif t_settle is None:
            t_settle = t
    return t_settle


def against_chrony_server(tool):
    port = 12320
    d = subprocess.Popen([CHRONYD, '-d', '-x', '-u', 'root', 'port %d' % port,
                          'allow 127.0.0.1', 'local stratum 8', 'cmdport 0',
                          'pidfile /run/chrony/server.pid'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ours = [start_server(tool, 12321 + k, SERVER_RUN + 5) for k in range(2)]
    try:
        time.sleep(2)  # chronyd selects its local reference
        p = subprocess.run([tool, 'sync', str(SERVER_RUN), '1', '1', 'xleave',
                            '127.0.0.1:%d' % port,
                            '127.0.0.1:12321', '127.0.0.1:12322'],
                           capture_output=True, text=True, timeout=90)
        _, final = parse_sync(p.stdout)
        print('sync xleave -> chronyd and two of ours: %s' % final)
        if p.returncode != 0 or final['updates'] < 5 or abs(final['offset']) > 2e-3:
            fail('the full client did not hold the system time: %s' % p.stdout[-1500:])
        if final['interleaved'] == 0:
            fail('no interleaved reply was used (chronyd answers interleaved requests)')
        if final['stratum'] not in (3, 9):
            fail('unexpected stratum through the system peer: %d' % final['stratum'])
    finally:
        d.terminate()
        d.wait(timeout=10)
        for s in ours:
            s.terminate()
            s.wait(timeout=10)


def comparison(tool, attempt):
    port = 12330 + attempt
    skew, ppm = 0.25, 30.0
    # The server outlives both clients by a little, then prints its counters and ends.
    srv = start_server(tool, port, RUN + 3, 'skew=%g' % skew, 'ppm=%g' % ppm, 'xleave')
    start = time.time()
    # AppArmor lets chronyd write only its own directories; /run is the namespace's tmpfs.
    logdir = '/run/chrony'
    os.makedirs(logdir, exist_ok=True)
    tracking = os.path.join(logdir, 'tracking.log')
    if os.path.exists(tracking):
        os.remove(tracking)  # a previous attempt's
    try:
        # chronyd -x: it tracks the server's time without touching the clock. Ours runs at
        # the same time, so both see the same server under the same host load. chronyd
        # sends from 127.0.0.2: the server limits each client address to a request every
        # 2 s, and two clients sharing 127.0.0.1 were kissed (chronyd then stopped
        # tracking after 6 s).
        c = subprocess.Popen([CHRONYD, '-d', '-x', '-u', 'root',
                              'server 127.0.0.1 port %d iburst minpoll 1 maxpoll 1 xleave' % port,
                              'bindacqaddress 127.0.0.2',
                              'cmdport 0', 'logdir %s' % logdir, 'log tracking measurements',
                              'pidfile %s' % os.path.join(logdir, 'client.pid')],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        c_start = time.time()
        s = subprocess.Popen([tool, 'sync', str(RUN), '1', '1', '127.0.0.1:%d' % port],
                             stdout=subprocess.PIPE, text=True)
        out = s.communicate(timeout=RUN + 60)[0]
        s_end = time.time()
        c.terminate()
        c.wait(timeout=10)
        chrony_freq = []
        try:
            with open(tracking) as f:
                for line in f:
                    cols = line.split()
                    if len(cols) > 5 and re.match(r'\d{4}-\d\d-\d\d', cols[0]):
                        t = calendar.timegm(time.strptime(cols[0] + ' ' + cols[1],
                                                          '%Y-%m-%d %H:%M:%S'))
                        chrony_freq.append((t - c_start, float(cols[4])))
        except OSError:
            fail('chronyd wrote no tracking log (%s holds %s)' % (logdir, os.listdir(logdir)))
        if not chrony_freq:
            fail('chronyd tracked nothing')
        # chrony's frequency is the clock's own error (ppm, + fast); the system clock is
        # 30 ppm slow against the server.
        chrony_target = -ppm
        chrony_end = chrony_freq[-1][1]
        chrony_settle = settled(chrony_freq, chrony_target, 1.0)
        print('chronyd -x: frequency %.3f ppm at the end (target %.1f), within 1 ppm from %s s'
              % (chrony_end, chrony_target, chrony_settle))
        adjust, final = parse_sync(out)
        ours = [(t, f * 1e6) for t, _, f in adjust]
        our_settle = settled(ours, ppm, 1.0)
        expected = skew + ppm * 1e-6 * (s_end - start)
        print('sync: frequency %.3f ppm at the end, within 1 ppm from %s s; offset %.6f s '
              '(server %.6f s)' % (final['frequency'] * 1e6, our_settle, final['offset'],
                                    expected))
        if abs(chrony_end - chrony_target) > 0.5:
            raise Void()
        if abs(final['frequency'] * 1e6 - ppm) > 2.0:
            fail('our frequency is off by more than 2 ppm')
        if abs(final['offset'] - expected) > 2e-3:
            fail('our clock is more than 2 ms from the server time')
        # Not asserted: the settling times. chronyd timestamps receptions in the kernel
        # (SO_TIMESTAMP); sntp-tool reads the clock when its coroutine runs, so on a
        # loaded host its samples carry the scheduling delay (phase 13's open item on
        # timestamp sources). The twin compares the algorithms without it
        # (ntp_full_test, "at poll 1").
        print('settled within 1 ppm: chronyd %s s, ours %s s' % (chrony_settle, our_settle))
    except BaseException:
        srv.terminate()
        raise
    replies, interleaved = finish_server(srv)
    print('server: %d replies, %d interleaved' % (replies, interleaved))
    if interleaved == 0:
        fail('chronyd (xleave) was never answered in interleaved mode')


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in ('server', 'comparison'):
        fail(__doc__)
    if not os.path.exists(CHRONYD):
        print('SKIP: chronyd not installed')
        return 77
    netns.reexec_in_netns(mount=True)
    netns.sh('mount', '-t', 'tmpfs', 'tmpfs', '/run/chrony')
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    if sys.argv[2] == 'server':
        against_chrony_server(sys.argv[1])
        print('PASS')
        return 0
    for attempt in range(ATTEMPTS):
        try:
            comparison(sys.argv[1], attempt)
            break
        except Void:
            print('chronyd did not converge on this input (the comparison is void); '
                  'attempt %d of %d' % (attempt + 1, ATTEMPTS))
    else:
        fail('chronyd did not converge in %d attempts (the comparison is void)' % ATTEMPTS)
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())
