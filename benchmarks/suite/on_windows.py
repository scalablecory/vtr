"""The suite with the servers and the load tool as programs of Windows (suite.py --windows).

PostgreSQL and memcached stay in WSL, as does this script; Windows' programs reach them there. Each
server and the load tool run in a job object, on the processors that the division gives them, by
Windows' numbers (servers/beside/Beside.cs). WSL is a virtual machine whose processors Windows puts
where it likes, so the databases can be on any of them.
"""
import contextlib
import fcntl
import os
import subprocess
import sys
import tempfile
import time

import beside

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = 'build/windows-clang'
LOAD = TREE + '/vtr/load/load.exe'
NOT_TOLD = ('On Windows nobody tells how busy the databases were, nor where in the computer they '
            'ran: a server that was not full may have waited for them.')
# Options of the load tool whose value is a file's name.
FILES = ('--trust', '--result')
NETSTAT = '/mnt/c/Windows/System32/NETSTAT.EXE'
MANY = 1000  # connections of one load
MOST_WAITING = 3000  # ports
PATIENCE = 150  # seconds; Windows gives a port back after 120


def programs():
    """Each server's program, vtr's by its name in the tree."""
    sys.path.insert(0, os.path.join(HERE, 'servers'))
    import build  # noqa: PLC0415 - it asks Windows where its folders are
    out = build.windows_out()
    return {'vtr': TREE + '/vtr/shop/shop.exe',
            'tokio': os.path.join(out, 'tokio/release/shop.exe'),
            'aspnet': os.path.join(out, 'aspnet/publish/shop/release_win-x64/shop.exe')}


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
    (http, clear, safe), _ = shop.server.there()
    tls = ['https://127.0.0.1:%d' % safe, '--trust', shop.certificate]
    return {'http1': ['http://127.0.0.1:%d' % http], 'https': tls,
            'h2c': ['http://127.0.0.1:%d' % clear, '--http2'],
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


def call_load(load, processors, words, said, patience):
    """Its exit status. Raises subprocess.TimeoutExpired."""
    with ports() if takes_many(words) else contextlib.nullcontext():
        return beside.run(load, words_for(words), processors, stdout=said, stderr=said,
                          timeout=patience).returncode
