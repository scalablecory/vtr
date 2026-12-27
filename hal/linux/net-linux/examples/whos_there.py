"""Runs whos_there in a network of its own (dns's small_network.py), where one computer has a web
server, one has none, and one lets callers wait."""
import pathlib
import socket
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'libraries/net/dns/examples'))
from small_network import A, enter, loses, run  # noqa: E402

enter({'attic.example': [(A, '127.0.0.2')], 'cellar.example': [(A, '127.0.0.3')],
       'garage.example': [(A, '127.0.0.4')]})
attic = socket.create_server(('127.0.0.2', 80))
# Its queue is full, and the system drops who comes then.
garage = socket.create_server(('127.0.0.4', 80), backlog=0)
waiting = []
for _ in range(4):
    caller = socket.socket()
    caller.setblocking(False)
    caller.connect_ex(('127.0.0.4', 80))
    waiting.append(caller)
run('attic.example', 'cellar.example', 'garage.example', 'moon.example')
loses('attic.example')
