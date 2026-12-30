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
PAUSES = ('Windows can leave the server or the load tool without a processor for a moment, and '
          'does not say so: the longest answer or P99 of one start says nothing about a server.')
# Options of the load tool whose value is a file's name.
FILES = ('--trust', '--result')
NETSTAT = '/mnt/c/Windows/System32/NETSTAT.EXE'
MANY = 1000  # connections of one load
MOST_WAITING = 3000  # ports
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


@contextlib.contextmanager
def ports():
    """While this is held, one load alone takes ports by the thousand: there are 16,384 for all
    programs of this computer, a person's browser among them."""
    with open(os.path.join(tempfile.gettempdir(), 'vtr-suite-ports.lock'), 'w',
              encoding='ascii') as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        end = time.monotonic() + PATIENCE
        while waiting_ports() > MOST_WAITING and time.monotonic() < end:
            time.sleep(5)
        yield


def takes_many(words):
    return '--connections' in words and int(words[words.index('--connections') + 1]) >= MANY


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
    with ports() if takes_many(words) else contextlib.nullcontext():
        for last in (False, True):
            begin = os.path.getsize(said.name)
            status = beside.run(load, words_for(words), processors, stdout=said, stderr=said,
                                timeout=patience).returncode
            if last or status == 0 or not did_not_start(said, begin):
                return status
            time.sleep(PAUSE)
