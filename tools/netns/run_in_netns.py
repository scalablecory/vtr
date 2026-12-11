#!/usr/bin/env python3
"""Run a command inside a fresh user+network namespace with optional interfaces.

usage: run_in_netns.py [--tap NAME] [--dummy NAME] [--addr CIDR] [--addr6 CIDR] -- command...
The first interface gets --addr (if given) and the 224.0.0.0/4 multicast route. IPv6 is
disabled on created interfaces so tests see no unsolicited kernel traffic, unless --addr6
gives one an IPv6 address (then without DAD, router solicitation or autoconfiguration).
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
    # An IPv6 address for the first interface: IPv6 then stays enabled there, without DAD,
    # router solicitation or autoconfiguration (only that address and the link-local).
    ap.add_argument('--addr6')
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
        conf = '/proc/sys/net/ipv6/conf/%s/' % name
        settings = ({'accept_ra': '0', 'router_solicitations': '0', 'accept_dad': '0',
                     'autoconf': '0'} if args.addr6 else {'disable_ipv6': '1'})
        for key, value in settings.items():
            try:
                with open(conf + key, 'w') as f:
                    f.write(value)
            except OSError:
                pass
        if args.addr:
            netns.sh('ip', 'addr', 'add', args.addr, 'dev', name)
        if args.addr6:
            netns.sh('ip', '-6', 'addr', 'add', args.addr6, 'dev', name, 'nodad')
        netns.sh('ip', 'link', 'set', name, 'up', 'multicast', 'on')
        netns.sh('ip', 'route', 'add', '224.0.0.0/4', 'dev', name)
    sys.exit(subprocess.call(cmd))


if __name__ == '__main__':
    main()
