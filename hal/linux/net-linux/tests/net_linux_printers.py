#!/usr/bin/env python3
"""A program that follows the printers of its network, and avahi in the place of a printer that is
on two links, in network namespaces without a way out. The program is told of the printer once,
with what it says of itself, and connects to it; keeps it by the other link when one is cut; is
told when it says goodbye; and finds it when it has IPv6 alone. Exits 77 where avahi-daemon is
not installed.

usage: net_linux_printers.py PROGRAM"""
import os
import re
import shutil
import signal
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', '..', 'tools', 'netns'))
import net_linux_beside_avahi as lab  # noqa: E402
import netns  # noqa: E402
import run_dir  # noqa: E402

# Two of the ways to print that one printer has, as printers announce them.
SERVICES = '''<?xml version="1.0"?>
<service-group><name>Hall printer</name>
<service><type>_printer._tcp</type><port>515</port></service>
<service><type>_ipp._tcp</type><port>631</port>
<txt-record>txtvers=1</txt-record><txt-record>ty=Model 5</txt-record></service>
</service-group>
'''
READY = '''
import socket
door = socket.create_server(("::", 631), family=socket.AF_INET6, dualstack_ipv6=True)
print("open", flush=True)
while True:
    door.accept()[0].sendall(b"ready")
'''


def in_space(neighbors, *command, **more):
    return subprocess.Popen(['nsenter', '-n', '-t', str(neighbors.space.pid), *command], **more)


def printer(neighbors, ipv4):
    """avahi, called hall, on the neighbor's ends of both links."""
    where = run_dir.make('printer')
    with open(where + '/conf', 'w') as f:
        f.write('[server]\nhost-name=hall\nallow-interfaces=a1,b1\nenable-dbus=no\n'
                f'use-ipv4={ipv4}\nuse-ipv6=yes\n'
                '[publish]\npublish-hinfo=no\npublish-workstation=no\n')
    with open(where + '/log', 'w') as log:
        return in_space(neighbors, 'avahi-daemon', '--no-drop-root', '--no-chroot', '--no-rlimits',
                        '-f', where + '/conf', stdout=log, stderr=log,
                        env=dict(os.environ, LD_PRELOAD=netns._shim(where, 'avahi_shim')))


def main():
    program_path = os.path.abspath(sys.argv[1])
    if shutil.which('avahi-daemon') is None:
        print('SKIP: avahi-daemon is not installed')
        sys.exit(77)
    netns.reexec_in_netns(mount=True)
    lab.sh('ip link set lo up; mount -t tmpfs none /run; mkdir /run/avahi-daemon;'
           'mount -t tmpfs none /etc/avahi; mkdir /etc/avahi/services')
    with open('/etc/avahi/services/printer.service', 'w') as f:
        f.write(SERVICES)
    neighbors = lab.Neighbors()
    server = in_space(neighbors, sys.executable, '-c', READY, stdout=subprocess.PIPE)
    started = [server]
    path = run_dir.make('printers') + '/log'

    def said():
        with open(path) as f:
            return f.read().splitlines()

    def next_line(seconds):
        """The line after those that were looked at."""
        lab.until('line %d of %s' % (len(seen) + 1, said()), lambda: len(said()) > len(seen),
                  seconds)
        seen.append(said()[len(seen)])
        return seen[-1]

    def expect(pattern, seconds):
        line = next_line(seconds)
        found = re.fullmatch(pattern, line)
        if not found:
            sys.exit('%r, not %s' % (line, pattern))
        return found

    seen = []
    try:
        server.stdout.readline()
        with open(path, 'w') as log:
            program = subprocess.Popen([program_path], stdout=log, stderr=log)
        started.append(program)
        avahi = printer(neighbors, ipv4='yes')
        started.append(avahi)
        four = r'Hall printer _ipp\._tcp at 10\.0\.([12])\.2:631'
        link = expect('found ' + four + ', a Model 5: ready', 15)[1]
        # The cable by which it is known is cut here: it is there by the other.
        lab.sh('ip link set %s0 down' % 'ab'[int(link) - 1])
        other = expect('changed ' + four + ', a Model 5: ready', 15)[1]
        lab.check('the link that is left', other, str(3 - int(link)))
        lab.sh('ip link set %s0 up' % 'ab'[int(link) - 1])
        avahi.send_signal(signal.SIGTERM)
        expect('gone ' + four, 5)
        lab.check('avahi', avahi.wait(10), 0)
        # IPv6 went with the cable that was cut, and is on the other link.
        avahi = printer(neighbors, ipv4='no')
        started.append(avahi)
        expect(r'found Hall printer _ipp\._tcp at \[fd0%s::2\]:631, a Model 5: ready' % other, 15)
        program.send_signal(signal.SIGTERM)
        lab.check('the program', program.wait(10), 0)
        lab.check('all that it said', said(), seen)
    finally:
        print('\n'.join(said() if os.path.exists(path) else []))
        for each in started:
            each.kill()
        neighbors.space.kill()
    print('ok')


if __name__ == '__main__':
    main()
