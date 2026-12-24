"""Runs dns_banner (the command given) in the examples' small network, where mail.example.com
answers at its IPv4 address and refuses at its IPv6 one."""
import socket
import threading
import time

from small_network import A, AAAA, enter, netns, run


def greet(listener):
    while True:
        connection, _ = listener.accept()
        for piece in (b'220 mail.exam', b'ple.com ready\r', b'\n'):  # as a network may cut it
            connection.sendall(piece)
            time.sleep(0.05)
        connection.close()


enter({
    'mail.example.com': [(AAAA, '2001:db8::25'), (A, '192.0.2.25')],
    'old.example.com': [(A, '192.0.2.99')],
})
for address in ('192.0.2.25/32', '192.0.2.99/32'):
    netns.sh('ip', 'addr', 'add', address, 'dev', 'lo')
netns.sh('ip', '-6', 'addr', 'add', '2001:db8::25/128', 'dev', 'lo', 'nodad')
server = socket.create_server(('192.0.2.25', 25))
threading.Thread(target=greet, args=(server,), daemon=True).start()
run('mail.example.com', '25')
run('old.example.com', '25')
run('nowhere.example.com', '25')
