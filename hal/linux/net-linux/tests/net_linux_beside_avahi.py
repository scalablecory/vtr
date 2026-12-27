#!/usr/bin/env python3
"""A program with a name of its own beside avahi, the responder of many Linux systems, on a
computer with two links, and a neighbor on each of them who asks. All in network namespaces
without a way out. What a user of the system must not notice is that the program runs:

  same-first   the computer is called coffee, and then the program comes and wants coffee; later
               avahi is started anew
  same-later   the program is coffee, and then the computer's responder comes, called coffee too
  same-second  they come within a second of each other, in both orders
  other        the computer is called kitchen, the program coffee

In each the computer keeps its name, both names have this computer's IPv4 and IPv6 addresses of
the link that asks (avahi leaves out the link-local one, also without the program), and the
program's service is found on coffee.local. After the program has ended the computer's name is
as before. Exits 77 where avahi-daemon is not installed.

Avahi compares an address that it hears with those that it has not asked for yet, has no
link-local one among them, and renames the computer. So a program that wants the computer's own
name says no address for seven seconds, which same-later sees. It takes the name then, and avahi
starts when the neighbors have heard it announced twice: in the second before, the conflict is
still there (README of neighbors, known hazards), which this test does not show.

usage: net_linux_beside_avahi.py PROGRAM same-first|same-later|same-second|other"""
import ctypes
import json
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', '..', 'tools', 'netns'))
import netns  # noqa: E402
import run_dir  # noqa: E402

LINKS = {'a': 1, 'b': 2}
PATIENCE = 10  # seconds for one answer, on a busy computer too
SILENCE = 7  # seconds in which a program says nothing of the computer's own name
WAITS = 'this computer has that name; waiting whether it answers for it itself'


def ask_here(name, link):
    """What this computer is told for `name`.local on `link`: all addresses."""
    print(json.dumps(sorted((netns.mdns_query(name, PATIENCE, 1, every=True) or []) +
                            (netns.mdns_query(name, PATIENCE, 28, link, every=True) or []))))


def listen_here(address):
    """Says so when it listens on the link of `address`; then, when coffee.local has been announced
    twice there, the time at which the first message with an address of the other computer came.
    The second announcement comes a second after the first (RFC 6762 8.3)."""
    other = socket.inet_aton(address[:-1] + '1')
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('224.0.0.251', 5353))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                 socket.inet_aton('224.0.0.251') + socket.inet_aton(address))
    # Only this link's: Linux gives a socket what others of the computer have joined for.
    s.setsockopt(socket.IPPROTO_IP, 49, 0)  # IP_MULTICAST_ALL
    s.settimeout(30)
    print('listens', flush=True)
    said = first = None
    while True:
        data = s.recv(9000)
        if other not in data:
            continue
        said = said or time.monotonic()
        if not data[2] & 0x80:
            continue
        if first is not None and time.monotonic() - first >= 0.9:
            break
        first = first or time.monotonic()
    print(said, flush=True)


def name_at(data, at):
    """The labels of a name in a message, and what comes behind it (RFC 1035 4.1.4)."""
    labels, end = [], None
    while data[at]:
        if data[at] >= 0xc0:
            end = end or at + 2
            at = (data[at] & 0x3f) << 8 | data[at + 1]
            continue
        labels.append(data[at + 1:at + 1 + data[at]].decode())
        at += 1 + data[at]
    return labels, end or at + 1


def ask_services_here():
    """What offers _http._tcp here: [instance, host, port], of the first answer that says it."""
    question = struct.pack('!6H', 7, 0, 1, 0, 0, 0) + b'\x05_http\x04_tcp\x05local\0'
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(PATIENCE)
    s.sendto(question + struct.pack('!HH', 12, 1), ('224.0.0.251', 5353))
    while True:
        data, _ = s.recvfrom(9000)
        questions, *counts = struct.unpack('!4H', data[4:12])
        at = 12
        for _ in range(questions):
            at = name_at(data, at)[1] + 4
        for _ in range(sum(counts)):
            owner, at = name_at(data, at)
            kind, size = struct.unpack('!H6xH', data[at:at + 10])
            if kind == 33:
                port, = struct.unpack('!H', data[at + 14:at + 16])
                print(json.dumps([owner[0], '.'.join(name_at(data, at + 16)[0]), port]))
                return
            at += 10 + size


def sh(command):
    return subprocess.run(command, shell=True, check=True, capture_output=True, text=True).stdout


def until(what, holds, seconds=30):
    end = time.monotonic() + seconds
    while not holds():
        if time.monotonic() > end:
            sys.exit('not within %d s: %s' % (seconds, what))
        time.sleep(0.1)


class Neighbors:
    """A computer that is on both links: a0 and b0 here are its a1 and b1."""

    def __init__(self):
        self.space = subprocess.Popen(['unshare', '-n', 'sleep', '300'])
        until('a second namespace', lambda: os.readlink('/proc/self/ns/net') !=
              os.readlink('/proc/%d/ns/net' % self.space.pid))
        for link, number in LINKS.items():
            sh(f'ip link add {link}0 type veth peer name {link}1 netns {self.space.pid}')
            sh(f'ip addr add 10.0.{number}.1/24 dev {link}0; ip link set {link}0 up;'
               f'ip addr add fd0{number}::1/64 dev {link}0 nodad')
            self.do(f'ip addr add 10.0.{number}.2/24 dev {link}1; ip link set {link}1 up;'
                    f'ip addr add fd0{number}::2/64 dev {link}1 nodad')
        until('addresses that nobody else has',
              lambda: 'tentative' not in sh('ip -6 addr') + self.do('ip -6 addr'))

    def do(self, command):
        return sh(f'nsenter -n -t {self.space.pid} sh -c "{command}"')

    def listen(self):
        """One listener on each link; each has begun."""
        heard = [subprocess.Popen(['nsenter', '-n', '-t', str(self.space.pid), sys.executable,
                                   os.path.abspath(__file__), '--listen', f'10.0.{number}.2'],
                                  stdout=subprocess.PIPE, text=True)
                 for number in LINKS.values()]
        for each in heard:
            check('a listener', each.stdout.readline(), 'listens\n')
        return heard

    def ask(self, link, *what):
        """What the neighbor on `link` is told: for a NAME its addresses, else who serves pages."""
        self.do(f'ip route replace 224.0.0.0/4 dev {link}1')
        said = subprocess.run(['nsenter', '-n', '-t', str(self.space.pid), sys.executable,
                               os.path.abspath(__file__), '--ask', *what, link + '1'],
                              check=True, capture_output=True, text=True)
        return json.loads(said.stdout)


class Avahi:
    def __init__(self, called, waits=True):
        self.dir = run_dir.make('beside-avahi')
        with open(self.dir + '/conf', 'w') as f:
            f.write(f'[server]\nhost-name={called}\nallow-interfaces=a0,b0\nenable-dbus=no\n'
                    '[publish]\npublish-hinfo=no\npublish-workstation=no\n')
        with open(self.dir + '/log', 'w') as log:
            self.process = subprocess.Popen(
                ['avahi-daemon', '--no-drop-root', '--no-chroot', '--no-rlimits', '-f',
                 self.dir + '/conf'], stdout=log, stderr=log,
                env=dict(os.environ, LD_PRELOAD=netns._shim(self.dir, 'avahi_shim')))
        if waits:
            self.wait_for_name()

    def wait_for_name(self):
        until('avahi has a name', lambda: 'Host name is' in self.log())

    def end(self):
        self.process.terminate()
        self.process.wait(10)

    def log(self):
        with open(self.dir + '/log') as f:
            return f.read()

    def names(self):
        return [line.split('Host name is ')[1].split('.local')[0]
                for line in self.log().splitlines() if 'Host name is' in line]


class Program:
    def __init__(self, path, waits=True):
        self.log = run_dir.make('coffee') + '/log'
        self.began = time.monotonic()
        with open(self.log, 'w') as f:
            self.process = subprocess.Popen([path, 'coffee'], stdout=f, stderr=f)
        if waits:
            self.wait_for_name()

    def wait_for_name(self):
        until('the program is coffee on both links',
              lambda: 'name coffee links 2 without 0' in self.said()[-1])

    def said(self):
        with open(self.log) as f:
            return f.read().splitlines() or ['']

    def end(self):
        self.process.send_signal(signal.SIGTERM)
        if self.process.wait(10) != 0:
            sys.exit('the program ended with %d' % self.process.returncode)


def addresses(link, link_local):
    """This computer's on `link`."""
    return sorted(each['local'] for each in
                  json.loads(sh(f'ip -j addr show dev {link}0'))[0]['addr_info']
                  if link_local or each['scope'] == 'global')


def check(what, got, wanted):
    if got != wanted:
        sys.exit('%s: %s, not %s' % (what, got, wanted))


def check_names(neighbors, holders, when):
    """`holders`: which responder has a name; the program tells the link-local address too."""
    for link in LINKS:
        for name, holder in holders.items():
            check('%s, %s.local on link %s' % (when, name, link), neighbors.ask(link, name),
                  addresses(link, link_local=holder == 'program'))


def check_no_conflict(avahi, called):
    check("the computer's names", set(avahi.names()), {called})
    check('a conflict that avahi saw', 'conflict' in avahi.log().lower(), False)


def start_together(neighbors, program_path):
    """The program and avahi, each up to 0.6 s before the other. Without the silence 14 of 18 such
    starts had the computer renamed."""
    for lead in (-0.5, -0.2, 0.3, 0.6):  # how much later avahi starts
        program = avahi = None
        try:
            if lead < 0:
                avahi = Avahi('coffee', waits=False)
                time.sleep(-lead)
            program = Program(program_path, waits=False)
            if lead > 0:
                time.sleep(lead)
                avahi = Avahi('coffee', waits=False)
            avahi.wait_for_name()
            program.wait_for_name()
            time.sleep(2)  # both have announced twice
            check_names(neighbors, {'coffee': 'avahi'}, 'avahi %.1f s later' % lead)
            check_no_conflict(avahi, 'coffee')
            program.end()
            avahi.end()
        finally:
            for each in (program, avahi):
                if each is not None:
                    each.process.kill()
                    print(avahi.log() if each is avahi else '\n'.join(program.said()), flush=True)


def main():
    if sys.argv[1] == '--listen':
        return listen_here(sys.argv[2])
    if sys.argv[1] == '--ask':
        return ask_here(*sys.argv[2:]) if len(sys.argv) == 4 else ask_services_here()
    program_path, manner = os.path.abspath(sys.argv[1]), sys.argv[2]
    if shutil.which('avahi-daemon') is None:
        print('SKIP: avahi-daemon is not installed')
        sys.exit(77)
    netns.reexec_in_netns(mount=True)
    sh('ip link set lo up; mount -t tmpfs none /run; mkdir /run/avahi-daemon')
    neighbors = Neighbors()
    called = 'kitchen' if manner == 'other' else 'coffee'
    if ctypes.CDLL(None).unshare(0x04000000) != 0:  # CLONE_NEWUTS: a host name of its own
        sys.exit('no namespace for a host name')
    # As systems have it: with a domain, and in the case that somebody typed.
    socket.sethostname(called.capitalize() + '.example.net')
    program = avahi = None
    try:
        if manner == 'same-second':
            start_together(neighbors, program_path)
            return
        if manner == 'same-later':
            heard = neighbors.listen()
            program = Program(program_path)
            for each in heard:
                silent = float(each.stdout.readline()) - program.began
                check('silent for %.2f s' % silent, silent >= SILENCE, True)
                each.wait(PATIENCE)
            check('why it is silent', WAITS in program.said()[0] + program.said()[1], True)
            check_names(neighbors, {'coffee': 'program'}, 'the program alone')
        avahi = Avahi(called)
        if program is None:
            check_names(neighbors, {called: 'avahi'}, 'avahi alone')
            program = Program(program_path)
        for turn in range(6):
            check_names(neighbors, {'coffee': 'program', called: 'avahi'}, 'both, turn %d' % turn)
        for link in LINKS:
            check('the service on link ' + link, neighbors.ask(link),
                  ['Coffee machine', 'coffee.local', 8080])
        check_no_conflict(avahi, called)
        if manner == 'same-first':
            avahi.end()
            print(avahi.log(), flush=True)
            avahi = Avahi(called)
            program.wait_for_name()
            time.sleep(2)
            check_names(neighbors, {called: 'avahi'}, 'avahi started anew')
            check_no_conflict(avahi, called)
        check("the program's names", {line.split()[1] for line in program.said()} - {'-'},
              {'coffee'})
        program.end()
        check_names(neighbors, {called: 'avahi'}, 'after the program')
        check("the computer's names afterwards", set(avahi.names()), {called})
        avahi.end()
    finally:
        if program is not None:
            print('\n'.join(program.said()))
            program.process.kill()
        if avahi is not None:
            print(avahi.log(), flush=True)
        neighbors.space.kill()
    print('ok')


if __name__ == '__main__':
    main()
