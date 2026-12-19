"""Owned subprocess fixture for nginx lifecycle tests, never a host module."""
import os
import signal
import socket
import sys
import time
from pathlib import Path

mode, root = sys.argv[1:3]
config = Path(root, 'nginx.conf').read_text()
for name in ('client_body', 'proxy', 'fastcgi', 'uwsgi', 'scgi'):
    if '%s_temp_path %s/%s;' % (name, root, name) not in config:
        sys.exit('unowned distro temporary path: ' + name)
if mode == 'fail':
    sys.exit('fixture startup diagnostic')
if mode == 'stubborn':
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    print('fixture ignores SIGTERM', flush=True)
if mode in ('never', 'stubborn'):
    while True:
        time.sleep(1)
if mode == 'delay':
    time.sleep(0.65)  # exceeds the former fixed half-second sleep
with socket.socket(fileno=int(os.environ['NGINX'].strip(';'))) as listener:
    while True:
        connection, _ = listener.accept()
        with connection:
            connection.recv(4096)
            try:
                response = b'HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\nfile 0\n'
                if mode == 'fragmented':
                    for byte in response:
                        connection.sendall(bytes([byte]))
                        time.sleep(0.001)
                else:
                    connection.sendall(response)
            except BrokenPipeError:
                pass
