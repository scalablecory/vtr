"""Draws ticket_machine's 100 numbers, eight visitors at a time, in a network of its own."""
import concurrent.futures
import pathlib
import socket
import subprocess
import sys
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402


def draw(_):
    """What the machine says to who connects; it may take a moment to be there."""
    for _ in range(200):
        try:
            with socket.create_connection(('127.0.0.1', 7001), timeout=20) as visitor:
                return visitor.makefile().read()
        except ConnectionRefusedError:
            time.sleep(0.05)
    return 'nobody is there'


netns.reexec_in_netns()
netns.sh('ip', 'link', 'set', 'lo', 'up')
with subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE) as machine:
    with concurrent.futures.ThreadPoolExecutor(8) as visitors:
        drawn = list(visitors.map(draw, range(100)))
    assert sorted(drawn) == sorted(f'number {i}\n' for i in range(1, 101)), drawn
    print(machine.stdout.read().decode(), end='', flush=True)
sys.exit(machine.returncode)
