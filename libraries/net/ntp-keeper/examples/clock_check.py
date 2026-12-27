"""Runs clock_check against two time servers in a network of its own: this machine alone, with a
small name server and the time servers on its loopback. No packet leaves it."""
import pathlib
import socket
import subprocess
import sys
import threading

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path[:0] = [str(ROOT / 'libraries/net/dns/examples'), str(ROOT / 'libraries/net/ntp/examples')]
import small_network  # noqa: E402
import time_servers  # noqa: E402


def serve(address, manner):
    server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    server.bind((address, 123))

    def answer():
        while True:
            request, sender = server.recvfrom(512)
            server.sendto(time_servers.reply(request, manner), sender)
    threading.Thread(target=answer, daemon=True).start()


small_network.enter({'time.lab.example': [(small_network.A, '127.0.0.2')],
                     'private.example': [(small_network.A, '127.0.0.3')]})
serve('127.0.0.2', 'ahead')  # by 1.25 s
serve('127.0.0.3', 'deny')
small_network.run('time.lab.example')
small_network.run('private.example', status=1)
small_network.run('nowhere.example', status=1)
# The system refuses what is sent there, with EACCES; a firewall's rule does it with EPERM.
subprocess.run(['ip', 'route', 'add', 'prohibit', '192.0.2.1'], check=True)
small_network.run('192.0.2.1', status=1)
small_network.loses('time.lab.example')
