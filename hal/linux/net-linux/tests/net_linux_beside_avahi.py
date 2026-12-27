#!/usr/bin/env python3
"""A program with a name of its own beside avahi, the responder of many Linux systems, on a
computer with two links, and a neighbor on each of them who asks. All in network namespaces
without a way out. What a user of the system must not notice is that the program runs:

  same-first  the computer is called coffee, and then the program comes and wants coffee
  same-later  the program is coffee, and then the computer's responder comes, called coffee too
  other       the computer is called kitchen, the program coffee

In each the computer keeps its name, both names have this computer's IPv4 and IPv6 addresses of
the link that asks (avahi leaves out the link-local one, also without the program), and the
program's service is found on coffee.local. After the program has ended the computer's name is
as before. Exits 77 where avahi-daemon is not installed.

In same-later avahi starts when the neighbors have heard the name announced twice. Between the
two it can take the second for a conflict, and call the computer coffee-2: avahi compares with
the records that it has not asked for yet, and has no link-local address among them. That is an
open fault of the program (plan, 12m, slice 7), which this test does not show.

usage: net_linux_beside_avahi.py PROGRAM same-first|same-later|other"""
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


def ask_here(name, link):
    """What this computer is told for `name`.local on `link`: all addresses."""
    print(json.dumps(sorted((netns.mdns_query(name, PATIENCE, 1, every=True) or []) +
                            (netns.mdns_query(name, PATIENCE, 28, link, every=True) or []))))


def listen_here(address):
    """Says so when it listens on the link of `address`, and when coffee.local has been announced
    twice there: the second time comes a second after the first (RFC 6762 8.3)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('224.0.0.251', 5353))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                 socket.inet_aton('224.0.0.251') + socket.inet_aton(address))
    # Only this link's: Linux gives a socket what others of the computer have joined for.
    s.setsockopt(socket.IPPROTO_IP, 49, 0)  # IP_MULTICAST_ALL
    s.settimeout(30)
    print('listens', flush=True)
    first = None
    while True:
        data = s.recv(9000)
        if not data[2] & 0x80 or b'\x06coffee\x05local' not in data:
            continue
        if first is not None and time.monotonic() - first >= 0.9:
            break
        first = first or time.monotonic()
    print('twice', flush=True)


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
    def __init__(self, called):
        self.dir = run_dir.make('beside-avahi')
        with open(self.dir + '/conf', 'w') as f:
            f.write(f'[server]\nhost-name={called}\nallow-interfaces=a0,b0\nenable-dbus=no\n'
                    '[publish]\npublish-hinfo=no\npublish-workstation=no\n')
        with open(self.dir + '/log', 'w') as log:
            self.process = subprocess.Popen(
                ['avahi-daemon', '--no-drop-root', '--no-chroot', '--no-rlimits', '-f',
                 self.dir + '/conf'], stdout=log, stderr=log,
                env=dict(os.environ, LD_PRELOAD=netns._shim(self.dir, 'avahi_shim')))
        until('avahi has a name', lambda: 'Host name is' in self.log())

    def log(self):
        with open(self.dir + '/log') as f:
            return f.read()

    def names(self):
        return [line.split('Host name is ')[1].split('.local')[0]
                for line in self.log().splitlines() if 'Host name is' in line]


class Program:
    def __init__(self, path):
        self.log = run_dir.make('coffee') + '/log'
        with open(self.log, 'w') as f:
            self.process = subprocess.Popen([path, 'coffee'], stdout=f, stderr=f)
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
    program = avahi = None
    try:
        if manner == 'same-later':
            heard = neighbors.listen()
            program = Program(program_path)
            for each in heard:
                check('announcements', each.stdout.readline(), 'twice\n')
                each.wait(PATIENCE)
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
        check("the computer's names", set(avahi.names()), {called})
        check('a conflict that avahi saw', 'conflict' in avahi.log().lower(), False)
        check("the program's names", {line.split()[1] for line in program.said()} - {'-'},
              {'coffee'})
        program.end()
        check_names(neighbors, {called: 'avahi'}, 'after the program')
        check("the computer's names afterwards", set(avahi.names()), {called})
        avahi.process.terminate()
        avahi.process.wait(10)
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
