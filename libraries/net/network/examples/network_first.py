"""Runs network_first while its server starts late, on this machine alone."""
import os
import socket
import subprocess
import sys

server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
server.bind(('127.0.0.1', 0))  # the port is taken, and nobody listens there yet
port = server.getsockname()[1]
print('$ network_first localhost 5432', flush=True)
ours, its_own = os.openpty()  # a terminal, so that each line comes when it is written
with subprocess.Popen(sys.argv[1:] + ['localhost', str(port)], stdout=its_own) as waits:
    os.close(its_own)
    lines = os.fdopen(ours)
    print(lines.readline().strip(), flush=True)  # it has tried once
    server.listen()
    print(lines.readline().strip(), flush=True)
sys.exit(waits.returncode)
