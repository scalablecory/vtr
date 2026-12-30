"""The suite with the servers and the load tool as programs of Windows (suite.py --windows).

This script stays in WSL, and so do PostgreSQL and memcached unless --databases gives them a machine
of their own (machine/place.py). The servers call them at WSL's own address (database.own_address),
not at Windows' 127.0.0.1, whose way into WSL stands still when much goes both ways on one
connection. Each server and the load tool run in a job object, on the processors that the division
gives them, by Windows' numbers (servers/beside/Beside.cs). WSL is a virtual machine whose
processors Windows puts where it likes, so the databases can be on any of them.
"""
import contextlib
import fcntl
import os
import subprocess
import tempfile
import time

import beside

TREE = 'build/windows-clang'
LOAD = TREE + '/vtr/load/load.exe'
PLACE = ('The databases ran in WSL, and each server called them there itself, at the address that '
         'WSL has on its own network with Windows. Windows puts the processors of WSL where it '
         'likes: at times the databases may have stood in the way of the server or the load tool.')
PRIORITY = ("The servers and the load tool ran at Windows' normal priority: at a low one Windows "
            'left them without a processor for up to half a second.')
# Options of the load tool whose value is a file's name.
FILES = ('--trust', '--result')
NETSTAT = '/mnt/c/Windows/System32/NETSTAT.EXE'
MANY = 1000  # connections of one load
MOST_WAITING = 3000  # ports
FIRST, LAST, FOR_THE_OTHERS = 49152, 65535, 4096  # ports, as in load/system_windows.cpp
MEANWHILE = 200  # that others may take until the load tool counts them itself
PATIENCE = 150  # seconds; Windows gives a port back after 120
# WSL's own word, and the load tool's when wslpath gave it no answer (load/cold_windows.cpp).
NOT_STARTED = (b'UtilAcceptVsock', b"(Windows' error 109)")
PAUSE = 5  # seconds


def path(name):
    """As Windows has it, of a file that need not be there."""
    folder, name = os.path.split(os.path.abspath(name))
    return beside.path(folder) + '\\' + name


def words_for(options):
    """The same options for the load tool on Windows."""
    return [path(word) if before in FILES else word
            for before, word in zip(['', *options], options)]


def address(shop, way):
    """What the load tool is told to ask a server there this way (suite.Measured.address)."""
    ports, _ = shop.server.there()
    return words_to_ask(*('127.0.0.1:%d' % port for port in ports), shop.certificate, way)


def words_to_ask(http, clear, safe, certificate, way):
    """The same for a server at these addresses."""
    tls = ['https://' + safe, '--trust', certificate]
    return {'http1': ['http://' + http], 'https': tls, 'h2c': ['http://' + clear, '--http2'],
            'h2': [*tls, '--http2'], 'h3': [*tls, '--http3']}[way]


def waiting_ports():
    """How many ports Windows keeps from everybody because their connection ended just now."""
    said = subprocess.run([NETSTAT, '-an', '-p', 'tcp'], stdin=subprocess.DEVNULL,
                          capture_output=True, check=False, cwd='/mnt/c')
    return said.stdout.count(b'TIME_WAIT')


def free_ports():
    """For new connections, as make_room() of load/system_windows.cpp counts them: a port counts
    as taken by whatever has it, over IPv4 or IPv6."""
    said = subprocess.run([NETSTAT, '-an'], stdin=subprocess.DEVNULL, capture_output=True,
                          check=False, cwd='/mnt/c').stdout.split(b'\n')
    lines = (line.split() for line in said)
    taken = {int(line[1].rpartition(b':')[2]) for line in lines if line[:1] == [b'TCP']}
    return sum(1 for port in range(FIRST, LAST + 1) if port not in taken)


def enough_ports(connections):
    return waiting_ports() <= MOST_WAITING and (
        not connections or free_ports() >= connections + FOR_THE_OTHERS + MEANWHILE)


@contextlib.contextmanager
def ports(connections=0):
    """While this is held, one load alone takes ports by the thousand: there are 16,384 for all
    programs of this computer, a person's browser among them. Of one whose `connections` are known
    it waits for as many as the load tool will want."""
    with open(os.path.join(tempfile.gettempdir(), 'vtr-suite-ports.lock'), 'w',
              encoding='ascii') as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        end = time.monotonic() + PATIENCE
        while not enough_ports(connections) and time.monotonic() < end:
            time.sleep(5)
        yield


def connections_of(words):
    return int(words[words.index('--connections') + 1]) if '--connections' in words else 0


def did_not_start(said, begin):
    """Whether WSL failed to start a program for the other side, by what `said` has from there on:
    the load tool, or what that asks here before its load. A busy computer does that."""
    with open(said.name, 'rb') as f:
        f.seek(begin)
        text = f.read()
    return any(sign in text for sign in NOT_STARTED)


def call_load(load, processors, words, said, patience):
    """Its exit status. One that did not start is started once more, and `said`, a file with a
    name, keeps the words of both. Raises subprocess.TimeoutExpired."""
    many = connections_of(words)
    with ports(many) if many >= MANY else contextlib.nullcontext():
        for last in (False, True):
            begin = os.path.getsize(said.name)
            status = beside.run(load, words_for(words), processors, stdout=said, stderr=said,
                                timeout=patience).returncode
            if last or status == 0 or not did_not_start(said, begin):
                return status
            time.sleep(PAUSE)
