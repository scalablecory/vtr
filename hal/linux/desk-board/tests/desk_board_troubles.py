#!/usr/bin/env python3
"""The troubles of a desk that runs a device's program (the guide's plant pot, PROGRAM), each in
a network namespace of its own with dnsmasq as the network's server, all at the same time. Prints
a line for each: how long the pot was away, whether it kept its address, and what it said.

A trouble ends the same way each time: somebody asks the pot and gets its answer, and then Ctrl-C
ends it within two seconds (eight where something is still to be finished), with its address given
back where there is a server that hears it.

usage: desk_board_troubles.py PROGRAM [--all] [--only NAME[,NAME]]

--all: also what takes more than half a minute (the device gone or the server late for 40 s)."""
import argparse
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402
import run_dir  # noqa: E402

FIRST, SECOND = '10.0.0.50,10.0.0.99', '10.0.0.150,10.0.0.199'
ADDRESS = '10.0.0.1/24'


def sh(line, **more):
    return subprocess.run(line, shell=True, check=True, **more)


class Failed(Exception):
    pass


class Desk:
    """The network, its server and the pot, in this namespace."""

    def __init__(self, program):
        self.program, self.pot, self.server = program, None, None
        self.guest = self.other = None  # a visitor, and another program on the same device
        os.chdir(run_dir.make('troubles'))
        sh('ip link set lo up')

    def make_device(self):
        sh('ip tuntap add dev tap0 mode tap && ip address add %s dev tap0 && '
           'ip link set tap0 up' % ADDRESS)

    def serve(self, addresses=FIRST, more=''):
        """Starts the server, which forgets what it gave before."""
        self.log = open('server.log', 'a+')
        self.server = subprocess.Popen(
            ('dnsmasq -d -C /dev/null -hR5 -p 0 --leasefile-ro -i tap0 -F %s %s' %
             (addresses, more)).split(), stdout=self.log, stderr=self.log)

    def stop_serving(self):
        self.server.terminate()
        self.server.wait()

    def start(self, before=''):
        self.said = open('pot.log', 'w+')
        self.pot = subprocess.Popen(before.split() + [self.program], stdout=self.said,
                                    stderr=self.said)

    def lines(self):
        return pathlib.Path('pot.log').read_text().splitlines()

    def server_says(self):
        path = pathlib.Path('server.log')
        return path.read_text() if path.exists() else ''

    def address(self):
        given = re.findall(r'DHCPACK\(tap0\) (\S+)', self.server_says())
        return given[-1] if given else None

    def answers(self, within=1.0):
        """Whether the pot answers a stranger at the address that it was given last."""
        address = self.address()
        return address is not None and subprocess.run(
            ['curl', '-s', '-m', str(within), address], capture_output=True).stdout.startswith(
                b'I am ')

    def until_answers(self, within):
        """The seconds that it takes the pot to answer."""
        begin = time.monotonic()
        while not self.answers():
            if self.pot.poll() is not None:
                raise Failed('the pot has ended: %s' % self.lines())
            if time.monotonic() - begin > within:
                raise Failed('no answer within %d s: %s' % (within, self.lines()))
            time.sleep(0.1)
        return time.monotonic() - begin

    def until(self, true, what, within=10):
        end = time.monotonic() + within
        while not true():
            if time.monotonic() > end:
                raise Failed('%s: not within %d s: %s' % (what, within, self.lines()))
            time.sleep(0.05)

    def end(self, gives_back=True, within=2):
        """Ctrl-C. Returns how long the end took."""
        address, before = self.address(), self.server_says().count('DHCPRELEASE')
        begin = time.monotonic()
        self.pot.send_signal(signal.SIGINT)
        try:
            status = self.pot.wait(10)
        except subprocess.TimeoutExpired as late:
            raise Failed('Ctrl-C does not end it') from late
        took = time.monotonic() - begin
        if status != 0:
            raise Failed('it ends with %d after Ctrl-C' % status)
        if took > within:
            raise Failed('it ends %.1f s after Ctrl-C' % took)
        if gives_back:
            self.until(lambda: self.server_says().count('DHCPRELEASE(tap0) %s' % address) > before,
                       'the address comes back', 2)
        return took

    def close(self):
        if self.other is not None:
            self.other.close()
        for process in (self.pot, self.server, self.guest):
            if process is not None and process.poll() is None:
                process.kill()
                process.wait()


def good_start(desk):
    desk.make_device()
    desk.serve()
    desk.start()
    desk.until_answers(20)


def away(seconds, by='down'):
    """The device is down, its cable out, or deleted and made again."""
    ways = {'down': ('ip link set tap0 down', 'ip link set tap0 up'),
            'cable': ('ip link set tap0 carrier off', 'ip link set tap0 carrier on'),
            'deleted': ('ip link del tap0', None)}

    def trouble(desk):
        good_start(desk)
        before = desk.address()
        out, back = ways[by]
        sh(out)
        time.sleep(seconds)
        if desk.answers(0.3):
            raise Failed('it answers without its network')
        sh(back) if back else desk.make_device()
        took = desk.until_answers(20)
        if desk.address() != before:
            raise Failed('another address: %s, then %s' % (before, desk.address()))
        desk.end()
        return 'answers %.1f s after its return, same address' % took
    return trouble


def taken_and_stopped(desk):
    """The program that has the device was stopped with Ctrl-Z; what is advised ends it."""
    make_taken(desk)
    desk.other.pot.send_signal(signal.SIGSTOP)
    desk.start()
    desk.pot.wait(10)
    said = desk.lines()[0]
    sh(said.partition('End it: ')[2])
    desk.other.pot.wait(10)
    return said


def server_late(seconds):
    def trouble(desk):
        desk.make_device()
        desk.start()
        time.sleep(seconds)
        desk.serve()
        took = desk.until_answers(90)
        desk.end()
        return 'answers %.1f s after the server is there' % took
    return trouble


def server_silent(desk):
    desk.make_device()
    desk.start()
    time.sleep(12)
    if desk.lines() != ['pot.local waits for a network']:
        raise Failed('it says %s' % desk.lines())
    return 'waits, and says so once; ends %.1f s after Ctrl-C' % desk.end(gives_back=False)


def server_full(desk):
    desk.make_device()
    desk.serve('10.0.0.50,10.0.0.50', '-G 02:00:00:00:00:09,10.0.0.50')
    desk.start()
    desk.until(lambda: 'no address available' in desk.server_says(), 'the server refuses')
    time.sleep(2)
    desk.stop_serving()
    desk.serve()
    took = desk.until_answers(40)
    desk.end()
    return 'waits; answers %.1f s after there is one' % took


def server_changed(desk):
    good_start(desk)
    before = desk.address()
    desk.stop_serving()
    desk.serve(SECOND)
    sh('ip link set tap0 carrier off')
    time.sleep(12)
    sh('ip link set tap0 carrier on')
    desk.until(lambda: desk.address() != before, 'another address', 30)
    took = desk.until_answers(20)
    said = [line for line in desk.lines() if desk.address() in line]
    desk.end()
    return 'moves from %s to %s, answers %.1f s later%s' % (
        before, desk.address(), took, '' if said else ', and does not say the new one')


def taken_later(desk):
    good_start(desk)
    sh('ip link del tap0 && ip tuntap add dev tap0 mode tap')
    other = os.open('/dev/net/tun', os.O_RDWR)
    import fcntl
    import struct
    fcntl.ioctl(other, 0x400454ca, struct.pack('16sH22x', b'tap0', 0x1002))
    sh('ip address add %s dev tap0 && ip link set tap0 up' % ADDRESS)
    desk.until(lambda: any('another program has tap0' in line for line in desk.lines()),
               'it says who has the device')
    time.sleep(3)
    if sum('another program has' in line for line in desk.lines()) != 1:
        raise Failed('said more than once: %s' % desk.lines())
    os.close(other)
    took = desk.until_answers(20)
    desk.end()
    return 'says once who has it; answers %.1f s after that one goes' % took


def refused(line, make, before=''):
    """A start that ends with 1 and this line."""
    def trouble(desk):
        make(desk)
        desk.start(before)
        status = desk.pot.wait(5)
        if status != 1 or not any(line in said for said in desk.lines()):
            raise Failed('ends with %d and says %s' % (status, desk.lines()))
        return desk.lines()[0]
    return trouble


def make_down(desk):
    desk.make_device()
    sh('ip link set tap0 down')


def make_taken(desk):
    desk.make_device()
    here = os.getcwd()
    desk.other = Desk(desk.program)
    desk.other.start()
    desk.other.until(lambda: desk.other.lines() != [], 'the first one starts')
    os.chdir(here)


def make_closed(desk):
    """A computer on which a user may not open /dev/net/tun."""
    desk.make_device()
    pathlib.Path('tun').touch(mode=0)
    sh('mount --bind tun /dev/net/tun')


NO_RIGHTS = 'setpriv --bounding-set=-dac_override,-dac_read_search,-net_admin'


def ends(state, gives_back, within=2):
    """Ctrl-C in a state that `state` brings about."""
    def trouble(desk):
        state(desk)
        return 'ends %.1f s after Ctrl-C%s' % (
            desk.end(gives_back, within), ', the address is given back' if gives_back else '')
    return trouble


def while_checked(desk):
    """The server has given the address, and the pot asks whether somebody else has it."""
    desk.make_device()
    desk.serve()
    desk.start()
    desk.until(lambda: desk.address() is not None, 'an address')


def without(line):
    def state(desk):
        good_start(desk)
        sh(line)
        time.sleep(1)
    return state


def without_server(desk):
    good_start(desk)
    desk.stop_serving()


def with_a_guest(desk):
    """Somebody has a connection open, and asks nothing."""
    good_start(desk)
    desk.guest = subprocess.Popen(
        ['python3', '-c', 'import socket, time\ns = socket.create_connection(("%s", 80))\n'
         's.send(b"GET / HT")\ntime.sleep(60)' % desk.address()])
    time.sleep(1)


TROUBLES = {
    'missing at the start': refused('there is no tap0. Make it:', lambda desk: None),
    'down at the start': refused('tap0 is down. Turn it on:', make_down),
    'taken at the start': refused('another program has tap0: ', make_taken),
    'taken by a program that is stopped': taken_and_stopped,
    'no right to TAP devices': refused('/dev/net/tun', make_closed, NO_RIGHTS),
    'down for 0.5 s': away(0.5),
    'down for 2 s': away(2),
    'down for 5 s': away(5),
    'down for 12 s': away(12),
    'down for 40 s': away(40),
    'cable out for 12 s': away(12, 'cable'),
    'cable out for 40 s': away(40, 'cable'),
    'deleted for 0.5 s': away(0.5, 'deleted'),
    'deleted for 2 s': away(2, 'deleted'),
    'deleted for 12 s': away(12, 'deleted'),
    'deleted for 40 s': away(40, 'deleted'),
    'taken by another program later': taken_later,
    'server late by 2 s': server_late(2),
    'server late by 15 s': server_late(15),
    'server late by 40 s': server_late(40),
    'server silent': server_silent,
    'server full': server_full,
    'server restarted with other addresses': server_changed,
    # dhcp's README: the check of the address ends first, or it could not be given back.
    'Ctrl-C while its address is checked': ends(while_checked, True, 8),
    'Ctrl-C while it serves': ends(good_start, True),
    # web::times::last_answers, 5 s, for who has begun to ask.
    'Ctrl-C with a request half sent': ends(with_a_guest, True, 8),
    'Ctrl-C with the cable out': ends(without('ip link set tap0 carrier off'), False),
    'Ctrl-C with the device down': ends(without('ip link set tap0 down'), False),
    'Ctrl-C with the device deleted': ends(without('ip link del tap0'), False),
    'Ctrl-C with the server gone': ends(without_server, False),
}
LONG = [name for name in TROUBLES if name.endswith((' 40 s', 'late by 15 s'))]


def one(name, program):
    """Runs a trouble in this process's namespace. The exit status of the process."""
    desk = Desk(program)
    try:
        print('%-38s %s' % (name, TROUBLES[name](desk)))
        return 0
    except (Failed, subprocess.SubprocessError) as why:
        print('%-38s FAIL: %s' % (name, why))
        return 1
    finally:
        desk.close()


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('program')
    options.add_argument('--all', action='store_true')
    options.add_argument('--only', type=lambda names: names.split(','))
    options = options.parse_args()
    mine = os.environ.get('VTR_TROUBLE')
    if mine is not None:
        netns.reexec_in_netns(mount=True)
        return one(mine, os.path.abspath(options.program))
    if not all(shutil.which(needed) for needed in ('dnsmasq', 'curl', 'setpriv', 'unshare')) or \
            subprocess.run(['unshare', '-Urnm', 'true'], capture_output=True).returncode != 0:
        print('SKIP: this system has no dnsmasq, curl, setpriv or network namespaces')
        return 77
    names = options.only or [n for n in TROUBLES if options.all or n not in LONG]
    running = [subprocess.Popen([sys.executable] + sys.argv, stdout=subprocess.PIPE,
                                env=dict(os.environ, VTR_TROUBLE=name)) for name in names]
    for process in running:
        print(process.communicate()[0].decode(), end='', flush=True)
    failed = sum(process.returncode != 0 for process in running)
    print('%d of %d troubles, %d failed' % (len(names), len(TROUBLES), failed))
    return 1 if failed or not names else 0


if __name__ == '__main__':
    sys.exit(main())
