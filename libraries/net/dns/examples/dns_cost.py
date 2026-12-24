"""Runs dns_cost (the command given) in the examples' small network."""
import socket

from small_network import A, enter, netns, run

enter({'www.example.com': [(A, '192.0.2.10')]})
netns.sh('ip', 'addr', 'add', '192.0.2.10/32', 'dev', 'lo')
listener = socket.create_server(('192.0.2.10', 80))  # connections wait in its queue
run()
