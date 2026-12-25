"""Starts http_report (the command given) and asks it as curl would: a short report, a HEAD,
one of a million rows read slowly at first, one that the client leaves after its first
piece, and one too large to make. Prints what the client sees and, after `server:`, what
the server said."""
import http.client
import socket
import subprocess
import sys
import time

server = subprocess.Popen(sys.argv[1:] + ['0'], stdout=subprocess.PIPE, text=True)


def said():
    print('  server: ' + server.stdout.readline().rstrip())


def framing(answer):  # how the client learns where the body ends
    length = answer.getheader('Content-Length')
    return f'Content-Length: {length}' if length else 'chunked'


try:
    port = int(server.stdout.readline().split(':')[2].split('/')[0])
    connection = http.client.HTTPConnection('127.0.0.1', port, timeout=60)

    print('GET /report?rows=3')
    connection.request('GET', '/report?rows=3')
    answer = connection.getresponse()
    print(f'  {answer.status} {answer.getheader("Content-Type")}, {framing(answer)}')
    for line in answer.read().decode().splitlines():
        print('  ' + line)
    said()

    print('HEAD /report?rows=1000000')
    connection.request('HEAD', '/report?rows=1000000')
    answer = connection.getresponse()
    answer.read()
    print(f'  {answer.status} {answer.getheader("Content-Type")}, no body')

    print('GET /report?rows=1000000 (nothing read for a second, then all at once)')
    connection.request('GET', '/report?rows=1000000')
    answer = connection.getresponse()
    total = len(answer.read(65536))
    time.sleep(1)
    with open(f'/proc/{server.pid}/status') as status:
        peak_kib = next(int(line.split()[1]) for line in status if line.startswith('VmHWM'))
    total += len(answer.read())
    print(f'  {answer.status}, {framing(answer)}, {total} bytes')
    small = 'yes' if peak_kib < 16384 else 'no'
    print(f'  the server\'s memory at its peak: under 16 MiB: {small}')
    said()

    print('GET /report?rows=10000000 (the client leaves after its first piece)')
    leaver = socket.create_connection(('127.0.0.1', port), timeout=60)
    leaver.sendall(b'GET /report?rows=10000000 HTTP/1.1\r\nHost: x\r\n\r\n')
    leaver.recv(65536)
    leaver.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, b'\x01\x00\x00\x00\x00\x00\x00\x00')
    leaver.close()  # a reset: what a closed browser tab sends
    said()

    print('GET /report?rows=99999999999')
    connection.request('GET', '/report?rows=99999999999')
    answer = connection.getresponse()
    print(f'  {answer.status} {answer.read().decode()}'.rstrip())
finally:
    server.kill()
    server.wait()
