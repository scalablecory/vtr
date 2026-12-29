"""An example with a real memcached, for one test alone, on 127.0.0.1 (tests/own_server.py), as a
person would type it. Where memcached is not there, the example is skipped."""
import contextlib
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../tests'))
from own_server import own_server  # noqa: E402

ON_WINDOWS = sys.argv[1].endswith('.exe')
numbers = []  # of sessions: another one each time, and shown as the same


@contextlib.contextmanager
def server():
    with own_server() as one:
        one.start()
        yield one


def reach_from_windows(on):
    """Waits until WSL has opened the server's port on Windows, up to some seconds after the server
    did here."""
    there = re.compile(r'127\.0\.0\.1:%d\s.*LISTENING' % on.port)
    end = time.monotonic() + 20
    while time.monotonic() < end:
        ports = subprocess.run(['/mnt/c/Windows/System32/netstat.exe', '-an', '-p', 'tcp'],
                               check=True, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE)
        if there.search(ports.stdout.decode(errors='replace')):
            return
        time.sleep(0.2)
    raise AssertionError('WSL does not pass the port on')


def run(on, *words, note=None):
    """Runs the example (this script's arguments), shows it with its server at its usual place, and
    gives the last line of what it said."""
    if ON_WINDOWS:
        reach_from_windows(on)
    done = subprocess.run([*sys.argv[1:], '127.0.0.1:%d' % on.port, *words], check=False,
                          timeout=40, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    name = os.path.basename(sys.argv[1]).removesuffix('.exe')
    line = ' '.join(['$', name, 'localhost', *words])
    said = line + ('   # %s' % note if note else '') + '\n' + done.stdout
    numbers.extend(re.findall('^[0-9a-f]{32}$', done.stdout, re.MULTILINE))
    for at, number in enumerate(numbers):
        said = said.replace(number, '%x3c09d2b7e55a18f6' % (at + 4))
    print(said.replace('127.0.0.1, port %d' % on.port, 'localhost, port 11211'), end='', flush=True)
    return done.stdout.splitlines()[-1]
