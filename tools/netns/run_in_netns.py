#!/usr/bin/env python3
"""Run a command inside a fresh user+network namespace with optional interfaces.

usage: run_in_netns.py [--tap NAME] [--dummy NAME] [--addr CIDR] -- command...
The first interface gets --addr (if given) and the 224.0.0.0/4 multicast route. IPv6 is
disabled on created interfaces so tests see no unsolicited kernel traffic.
"""
import argparse
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import netns  # noqa: E402


def main():
    if '--' not in sys.argv:
        sys.exit('usage: run_in_netns.py [options] -- command...')
    i = sys.argv.index('--')
    ap = argparse.ArgumentParser()
    ap.add_argument('--tap')
    ap.add_argument('--dummy')
    ap.add_argument('--addr')
    args = ap.parse_args(sys.argv[1:i])
    cmd = sys.argv[i + 1:]
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    name = args.tap or args.dummy
    if args.tap:
        netns.sh('ip', 'tuntap', 'add', 'dev', args.tap, 'mode', 'tap')
    if args.dummy:
        netns.sh('ip', 'link', 'add', args.dummy, 'type', 'dummy')
    if name:
        try:
            with open('/proc/sys/net/ipv6/conf/%s/disable_ipv6' % name, 'w') as f:
                f.write('1')
        except OSError:
            pass
        if args.addr:
            netns.sh('ip', 'addr', 'add', args.addr, 'dev', name)
        netns.sh('ip', 'link', 'set', name, 'up', 'multicast', 'on')
        netns.sh('ip', 'route', 'add', '224.0.0.0/4', 'dev', name)
    sys.exit(subprocess.call(cmd))


if __name__ == '__main__':
    main()
