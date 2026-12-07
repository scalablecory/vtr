#!/usr/bin/env python3
"""Phase 0 probe: can this machine (or CI runner) build the M1 test network without root?

User+network namespace, TAP device with a multicast route, dnsmasq as DHCP server, and QEMU
attached to the TAP running the smoke image. usage: netns_probe.py <boot_smoke.img>
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
import netns  # noqa: E402

netns.reexec_in_netns()
import qemu_run  # noqa: E402

netns.setup_tap()
d = netns.Dnsmasq()
try:
    g = qemu_run.Guest(sys.argv[1], netdev='tap,id=n0,ifname=tap0,script=no,downscript=no')
    try:
        ok = g.wait_exit(60) == qemu_run.SUCCESS and 'vtr boot smoke' in g.output
    finally:
        g.kill()
finally:
    d.stop()
print('netns probe: %s' % ('ok' if ok else 'FAILED'))
sys.exit(0 if ok else 1)
