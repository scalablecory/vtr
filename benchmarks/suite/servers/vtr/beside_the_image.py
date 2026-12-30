#!/usr/bin/env python3
"""Runs a command on a computer of its own that has a cable to image.py's machine.

Usage: beside_the_image.py COMMAND...     (conformance.py, or a load tool with its databases)

QEMU's own network lets one connection wait at a port, and carries each byte by one thread. Here
the command and all that it starts are in a network namespace, which needs no rights and changes
nothing outside; image.py finds the cable `tap0` in it. 127.0.0.1 is the address of both
computers, as on one: Linux leads a connection to a port of the machine's into the cable, and one
from the machine to 10.0.2.2 to this side's loopback, where it seems to come from 127.0.0.1 (the
databases take no others)."""
import os
import signal
import socket
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', '..', 'tools', 'netns'))
import run_dir  # noqa: E402

CABLE, HERE_IS, MACHINE = 'tap0', '10.0.2.2', '10.0.2.15'


def here():
    """Whether this process is in such a network."""
    return os.environ.get('VTR_BESIDE_THE_IMAGE') == '1' and \
        CABLE in [name for _, name in socket.if_nameindex()]


def sh(line):
    subprocess.run(line.split(), check=True)


def lead_to_the_machine(port):
    """What this side asks of 127.0.0.1:`port`, by TCP or UDP, goes to the machine from now on."""
    for protocol in ('tcp', 'udp'):
        rule = 'OUTPUT -d 127.0.0.1 -p %s --dport %d -j DNAT --to %s' % (protocol, port, MACHINE)
        known = subprocess.run(['iptables', '-t', 'nat', '-C', *rule.split()], check=False,
                               stderr=subprocess.DEVNULL)
        if known.returncode:
            sh('iptables -t nat -A ' + rule)


def lay_the_cable():
    sh('ip link set lo up')
    sh('ip tuntap add dev %s mode tap user %d' % (CABLE, os.getuid()))
    sh('ip addr add %s/24 dev %s' % (HERE_IS, CABLE))
    sh('ip link set %s up' % CABLE)
    with open('/proc/sys/net/ipv4/conf/%s/route_localnet' % CABLE, 'w', encoding='ascii') as f:
        f.write('1')
    sh('iptables -t nat -A PREROUTING -i %s -d %s -p tcp -j DNAT --to 127.0.0.1' %
       (CABLE, HERE_IS))
    sh('iptables -t nat -A INPUT -s %s -p tcp -j SNAT --to 127.0.0.1' % MACHINE)
    sh('iptables -t nat -A POSTROUTING -o %s -s 127.0.0.1 -j SNAT --to %s' % (CABLE, HERE_IS))


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ('-h', '--help'):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    if os.environ.get('VTR_BESIDE_THE_IMAGE') != '1':
        # The same user: PostgreSQL refuses to run as root.
        os.environ['VTR_BESIDE_THE_IMAGE'] = '1'
        os.execvp('unshare', ['unshare', '-Un', '--map-current-user', '--keep-caps',
                              sys.executable, *sys.argv])
    lay_the_cable()
    leases = run_dir.make('beside-the-image')
    with subprocess.Popen(
            ['dnsmasq', '--keep-in-foreground', '--conf-file=/dev/null', '--port=0',
             '--interface=' + CABLE, '--bind-interfaces', '--no-ping', '--log-facility=-',
             '--dhcp-range=%s,%s,1h' % (MACHINE, MACHINE), '--dhcp-authoritative',
             '--pid-file=' + os.path.join(leases, 'pid'),
             '--dhcp-leasefile=' + os.path.join(leases, 'leases')],
            stderr=subprocess.DEVNULL) as addresses:
        try:
            with subprocess.Popen(sys.argv[1:]) as command:
                for number in (signal.SIGTERM, signal.SIGINT):
                    signal.signal(number, lambda sent, _: command.send_signal(sent))
                return command.wait()
        finally:
            addresses.terminate()


if __name__ == '__main__':
    sys.exit(main())
