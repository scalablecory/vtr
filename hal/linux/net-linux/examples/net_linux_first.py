"""Rings net_linux_first's bell three times, in a network of this process alone."""
import pathlib
import socket
import subprocess
import sys
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402


def ring(address):
    """What the bell says to who connects; it may take a moment to be there."""
    for _ in range(200):
        try:
            with socket.create_connection((address, 7000), timeout=20) as visitor:
                return visitor.makefile().read()
        except ConnectionRefusedError:
            time.sleep(0.05)
    return 'nobody is at home'


netns.reexec_in_netns()
netns.sh('ip', 'link', 'set', 'lo', 'up')
with subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE) as bell:
    for caller in ('127.0.0.1', '::1', '127.0.0.1'):
        assert ring(caller) == 'somebody comes\n'
    print(bell.stdout.read().decode(), end='', flush=True)
sys.exit(bell.returncode)
