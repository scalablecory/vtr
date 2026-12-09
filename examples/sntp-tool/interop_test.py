#!/usr/bin/env python3
"""SNTP interoperability with chrony, in an unprivileged network namespace (loopback).

1. chronyd serves (local reference, stratum 8, clock not touched); `sntp_tool query` asks it
   and must get a sample with a sane offset.
2. `sntp_tool serve` answers; `chronyd -Q` (measure once, set nothing) queries it and must
   report the system clock wrong by under 0.1 s.

Usage: interop_test.py SNTP_TOOL
"""
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools',
                                'netns'))
import netns  # noqa: E402

CHRONYD = '/usr/sbin/chronyd'


def fail(msg):
    print('FAIL: ' + msg)
    sys.exit(1)


def chrony_serves(tool):
    port = 12300
    # Directives on the command line: chronyd's AppArmor profile does not let it read a
    # configuration file of ours. -x: never touch the clock.
    d = subprocess.Popen([CHRONYD, '-d', '-x', '-u', 'root', 'port %d' % port,
                          'allow 127.0.0.1', 'local stratum 8', 'cmdport 0',
                          'pidfile /run/chrony/server.pid'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        last = ''
        for _ in range(20):  # chronyd takes a moment to bind and select its local reference
            time.sleep(0.5)
            p = subprocess.run([tool, 'query', '127.0.0.1', str(port)], capture_output=True,
                               text=True, timeout=30)
            last = p.stdout.strip()
            if p.returncode == 0:
                break
        m = re.match(r'offset (-?[0-9.]+) delay ([0-9.]+) stratum (\d+)', last)
        if not m:
            fail('our client got no sample from chronyd: %r' % last)
        offset, delay, stratum = float(m.group(1)), float(m.group(2)), int(m.group(3))
        print('chronyd -> sntp_tool: offset %.6f s, delay %.6f s, stratum %d' %
              (offset, delay, stratum))
        if abs(offset) > 0.1 or delay > 0.1 or stratum != 8:
            fail('implausible sample from chronyd: %s' % last)
    finally:
        d.terminate()
        d.wait(timeout=10)


def we_serve(tool):
    port = 12301
    srv = subprocess.Popen([tool, 'serve', str(port), '30'], stdout=subprocess.PIPE, text=True)
    try:
        if srv.stdout.readline().strip() != 'ready':
            fail('sntp_tool serve did not start')
        q = subprocess.run([CHRONYD, '-Q', '-t', '20', '-u', 'root',
                            'server 127.0.0.1 port %d iburst maxsamples 4' % port,
                            'pidfile /run/chrony/query.pid', 'cmdport 0'],
                           capture_output=True, text=True, timeout=60)
        out = q.stdout + q.stderr
        m = re.search(r'wrong by (-?[0-9.]+) seconds', out)
        if not m:
            fail('chronyd -Q did not measure our server: %r' % out)
        wrong = float(m.group(1))
        print('sntp_tool -> chronyd -Q: clock wrong by %.6f s' % wrong)
        if abs(wrong) > 0.1:
            fail('chronyd measured an implausible offset from our server: %s' % out)
    finally:
        srv.terminate()
        srv.wait(timeout=10)


def main():
    if len(sys.argv) != 2:
        fail(__doc__)
    if not os.path.exists(CHRONYD):
        print('SKIP: chronyd not installed')
        return 77  # ctest SKIP_RETURN_CODE: reported as skipped, never as passed
    # A mount namespace too: /run/chrony (owned by the real _chrony user, and the only place
    # the AppArmor profile lets chronyd write its pid file) is replaced by a private tmpfs.
    netns.reexec_in_netns(mount=True)
    netns.sh('mount', '-t', 'tmpfs', 'tmpfs', '/run/chrony')
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    chrony_serves(sys.argv[1])
    we_serve(sys.argv[1])
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())
