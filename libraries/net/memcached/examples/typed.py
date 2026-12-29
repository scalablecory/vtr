"""An example with a real memcached, for one test alone, on 127.0.0.1 (tests/own_server.py), as a
person would type it. Where memcached is not there, the example is skipped."""
import contextlib
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../tests'))
from own_server import own_server  # noqa: E402

numbers = []  # of sessions: another one each time, and shown as the same


@contextlib.contextmanager
def server():
    with own_server() as one:
        one.start()
        yield one


def run(on, *words, note=None):
    """Runs the example (this script's arguments), shows it with its server at its usual place, and
    gives the last line of what it said."""
    done = subprocess.run([*sys.argv[1:], '127.0.0.1:%d' % on.port, *words], check=False,
                          timeout=40, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    line = ' '.join(['$', os.path.basename(sys.argv[1]), 'localhost', *words])
    said = line + ('   # %s' % note if note else '') + '\n' + done.stdout
    numbers.extend(re.findall('^[0-9a-f]{32}$', done.stdout, re.MULTILINE))
    for at, number in enumerate(numbers):
        said = said.replace(number, '%x3c09d2b7e55a18f6' % (at + 4))
    print(said.replace('127.0.0.1, port %d' % on.port, 'localhost, port 11211'), end='', flush=True)
    return done.stdout.splitlines()[-1]
