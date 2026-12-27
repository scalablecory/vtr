"""Runs knock (the command given) in dns's small network, where a printer of /etc/hosts and a
shop that the name server knows listen, and nobody else does."""
import pathlib
import socket
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'libraries/net/dns/examples'))
from small_network import A, enter, loses, put_file, run  # noqa: E402

enter({'shop.example.com': [(A, '127.0.0.8')]})
put_file('/etc/hosts', '127.0.0.1 localhost\n127.0.0.7 printer.office printer\n')
listening = [socket.create_server(address) for address in (('127.0.0.7', 631), ('127.0.0.8', 80))]
run('printer', '631')
run('shop.example.com', '80')
run('printer', '80')
run('nowhere.example.com', '80')
loses('printer', '631')
