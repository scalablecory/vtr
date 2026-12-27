"""Runs dns_banner (the command given) in the examples' small network, where mail.example.com
answers at its IPv4 address and refuses at its IPv6 one, and three other servers do not greet
as they should."""
import socket
import struct
import threading
import time

from small_network import A, AAAA, enter, loses, netns, run


def greet(connection):
    for piece in (b'220 mail.exam', b'ple.com ready\r', b'\n'):  # as a network may cut it
        connection.sendall(piece)
        time.sleep(0.05)
    connection.close()


def hang_up(connection):
    connection.sendall(b'421 too bu')
    connection.close()


def reset(connection):
    connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
    connection.close()


def say_nothing(connection):
    kept.append(connection)


def serve(listener, manner):
    while True:
        manner(listener.accept()[0])


kept = []
manners = {
    'mail.example.com': ('192.0.2.25', greet),
    'busy.example.com': ('192.0.2.26', hang_up),
    'broken.example.com': ('192.0.2.27', reset),
    'silent.example.com': ('192.0.2.28', say_nothing),
}
names = {name: [(A, address)] for name, (address, _) in manners.items()}
names['mail.example.com'].insert(0, (AAAA, '2001:db8::25'))
names['old.example.com'] = [(A, '192.0.2.99')]
enter(names)
for address in [a for a, _ in manners.values()] + ['192.0.2.99']:
    netns.sh('ip', 'addr', 'add', address + '/32', 'dev', 'lo')
netns.sh('ip', '-6', 'addr', 'add', '2001:db8::25/128', 'dev', 'lo', 'nodad')
for address, manner in manners.values():
    listener = socket.create_server((address, 25))
    threading.Thread(target=serve, args=(listener, manner), daemon=True).start()
run('mail.example.com', '25')
loses('mail.example.com', '25')
run('busy.example.com', '25', status=1)
run('broken.example.com', '25', status=1)
run('silent.example.com', '25', '1', status=1)
run('old.example.com', '25', status=1)
run('nowhere.example.com', '25', status=1)
