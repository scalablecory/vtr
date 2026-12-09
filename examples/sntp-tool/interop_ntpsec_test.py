#!/usr/bin/env python3
"""SNTP interoperability with ntpsec's ntpd and ntpdig, in an unprivileged network namespace.

1. `sntp_tool serve` answers on 10.9.0.2; ntpd (10.9.0.1) takes it as its only server
   and must select it: ntpd's full clock filter and selection accept our replies (it
   cannot set the clock here, which does not stop it from synchronizing).
2. Once ntpd is synchronized, `sntp_tool query` asks ntpd and must get a sample of
   stratum 3 (ours plus one) with a sane offset; before that ntpd kisses (INIT), which
   our client must report as a kiss, not take as time.
3. ntpdig (ntpsec's SNTP client) asks our server and must report stratum 2.

ntpsec conflicts with chrony as a package, so it is not installed: fetch it with
tools/interop/fetch-ntpsec.sh (no root), or install it and the test uses /usr/sbin/ntpd.

Usage: interop_ntpsec_test.py SNTP_TOOL
"""
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.join(HERE, '..', '..')
sys.path.insert(0, os.path.join(REPO, 'tools', 'netns'))
import netns  # noqa: E402

FETCHED = os.path.join(REPO, 'build', 'interop', 'ntpsec', 'root')


def fail(msg):
    print('FAIL: ' + msg)
    sys.exit(1)


def find_ntpsec():
    """(ntpd, ntpdig command prefix, environment) or None."""
    if os.path.exists(os.path.join(FETCHED, 'usr', 'sbin', 'ntpd')):
        env = dict(os.environ, PYTHONPATH=os.path.join(FETCHED, 'usr', 'lib', 'python3',
                                                       'dist-packages'))
        return (os.path.join(FETCHED, 'usr', 'sbin', 'ntpd'),
                [sys.executable, os.path.join(FETCHED, 'usr', 'bin', 'ntpdig')], env)
    if os.path.exists('/usr/sbin/ntpd') and os.path.exists('/usr/bin/ntpdig'):
        return '/usr/sbin/ntpd', ['/usr/bin/ntpdig'], dict(os.environ)
    return None


def main():
    if len(sys.argv) != 2:
        fail(__doc__)
    found = find_ntpsec()
    if not found:
        print('SKIP: ntpsec not found (run tools/interop/fetch-ntpsec.sh)')
        return 77  # ctest SKIP_RETURN_CODE: reported as skipped, never as passed
    ntpd, ntpdig, env = found
    tool = sys.argv[1]
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    # ntpd refuses loopback addresses other than its own as servers: two on a dummy link.
    netns.sh('ip', 'link', 'add', 'd0', 'type', 'dummy')
    netns.sh('ip', 'addr', 'add', '10.9.0.1/24', 'dev', 'd0')
    netns.sh('ip', 'addr', 'add', '10.9.0.2/24', 'dev', 'd0')
    netns.sh('ip', 'link', 'set', 'd0', 'up')

    srv = subprocess.Popen([tool, 'serve', '123', '100', '10.9.0.2'], stdout=subprocess.PIPE,
                           text=True)
    work = tempfile.mkdtemp(prefix='vtr-ntpsec-')
    conf = os.path.join(work, 'ntp.conf')
    with open(conf, 'w') as f:
        f.write('interface ignore wildcard\ninterface listen 10.9.0.1\n'
                'server 10.9.0.2 iburst minpoll 3 maxpoll 3\n')
    d = None
    try:
        if srv.stdout.readline().strip() != 'ready':
            fail('sntp_tool serve did not start')
        d = subprocess.Popen([ntpd, '-n', '-g', '-c', conf], stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        kissed, last = False, ''
        for _ in range(60):  # iburst: ntpd selects a server after a few exchanges
            time.sleep(1)
            p = subprocess.run([tool, 'query', '10.9.0.1', '123'], capture_output=True,
                               text=True, timeout=30)
            last = (p.stdout + p.stderr).strip()
            if p.returncode == 0:
                break
            kissed |= 'kiss' in last
        m = re.match(r'offset (-?[0-9.]+) delay ([0-9.]+) stratum (\d+)', last)
        if not m:
            fail('ntpd did not synchronize to our server, or our client got no sample: %r'
                 % last)
        offset, delay, stratum = float(m.group(1)), float(m.group(2)), int(m.group(3))
        print('sntp_tool serve -> ntpd -> sntp_tool query: offset %.6f s, delay %.6f s, '
              'stratum %d (unsynchronized ntpd kissed first: %s)' %
              (offset, delay, stratum, kissed))
        if abs(offset) > 0.1 or delay > 0.1 or stratum != 3:
            fail('implausible sample from ntpd: %s' % last)
        q = subprocess.run(ntpdig + ['-t', '3', '10.9.0.2'], capture_output=True, text=True,
                           timeout=30, env=env)
        out = q.stdout + q.stderr
        m = re.search(r' ([+-][0-9.]+) \+/- ([0-9.]+) 10\.9\.0\.2 s(\d+)', out)
        if not m:
            fail('ntpdig did not measure our server: %r' % out)
        print('sntp_tool serve -> ntpdig: offset %s s, stratum %s' % (m.group(1), m.group(3)))
        if abs(float(m.group(1))) > 0.1 or m.group(3) != '2':
            fail('implausible measurement from ntpdig: %s' % out)
    finally:
        if d:
            d.terminate()
            d.wait(timeout=10)
        srv.terminate()
        srv.wait(timeout=10)
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())
