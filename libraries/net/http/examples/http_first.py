"""Starts http_first (the command given) and talks to it as curl would: a short text, a
text of 100 MiB sent in pieces as it is made, and the wrong path."""
import http.client
import subprocess
import sys

server = subprocess.Popen(sys.argv[1:] + ['0'], stdout=subprocess.PIPE, text=True)
try:
    port = int(server.stdout.readline().split(':')[2].split('/')[0])
    connection = http.client.HTTPConnection('127.0.0.1', port, timeout=60)

    def call(method, path, body=None, say=''):
        print(f'{method} {path} {say}'.rstrip())
        connection.request(method, path, body)
        answer = connection.getresponse()
        print(f'  {answer.status} {answer.read().decode()}'.rstrip())

    poem = b'The fog comes\non little cat feet.\n\nIt sits looking\nover harbor and city\n'
    call('POST', '/count', poem, '(a poem of 5 lines)')

    def book():  # 1600 pieces of 64 KiB, sent chunked: no length known ahead
        line = b'all work and no play makes jack a dull boy\n'
        piece = line * (65536 // len(line))
        for _ in range(100 * 1024 * 1024 // len(piece)):
            yield piece
    call('POST', '/count', book(), '(a text of 100 MiB, sent as it is made)')
    with open(f'/proc/{server.pid}/status') as status:
        peak_kib = next(int(line.split()[1]) for line in status if line.startswith('VmHWM'))
    small = 'yes' if peak_kib < 16384 else 'no'
    print(f'  the server\'s memory at its peak: under 16 MiB: {small}')
    call('GET', '/count')
finally:
    server.kill()
    server.wait()
