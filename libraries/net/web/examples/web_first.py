"""Starts web_first (the command given) and talks to it as curl and a browser's EventSource
would: reads and switches lamps, asks for what is not there, and follows the changes."""
import http.client
import socket
import subprocess
import sys

server = subprocess.Popen(sys.argv[1:] + ['0'], stdout=subprocess.PIPE, text=True)
try:
    port = int(server.stdout.readline().split(':')[2].split('/')[0])
    connection = http.client.HTTPConnection('127.0.0.1', port, timeout=10)

    def call(method, path, accept=None):
        connection.request(method, path, headers={'Accept': accept} if accept else {})
        answer = connection.getresponse()
        body = answer.read().decode().rstrip().replace('\n', ' | ')
        allow = answer.getheader('Allow')
        print(f'{method} {path}{" (Accept: " + accept + ")" if accept else ""}')
        print(f'  {answer.status} {body}{"  Allow: " + allow if allow else ""}'.rstrip())

    events = socket.create_connection(('127.0.0.1', port), timeout=10)
    events.sendall(b'GET /changes HTTP/1.1\r\nHost: x\r\nAccept: text/event-stream\r\n\r\n')
    stream = events.makefile('rb')
    while stream.readline() not in (b'\r\n', b''):  # the head
        pass

    def event():  # the data line of the next event, in its chunk
        while True:
            raw = stream.readline()
            if not raw:
                raise EOFError('the events stream ended')
            line = raw.decode().strip()
            if line.startswith('data:'):
                return line

    print('GET /changes (held open)')
    print('  ' + event())
    call('GET', '/lamps')
    call('POST', '/lamps/1/on')
    print('  event: ' + event())
    call('POST', '/lamps/2/on')
    print('  event: ' + event())
    call('GET', '/lamps/1')
    events.close()  # the page is closed: the server's loop ends

    print()
    call('GET', '/lamps/7')
    call('GET', '/lamps/x')
    call('DELETE', '/lamps/1')
    call('POST', '/lamps')
    call('BREW', '/lamps')
finally:
    server.kill()
    server.wait()
