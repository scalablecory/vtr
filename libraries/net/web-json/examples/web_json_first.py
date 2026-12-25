"""Starts web_json_first (the command given) and talks to it as curl would, printing what a
person sees: the call, and the status and body of the answer."""
import http.client
import subprocess
import sys

server = subprocess.Popen(sys.argv[1:] + ['0'], stdout=subprocess.PIPE, text=True)
try:
    port = int(server.stdout.readline().split(':')[2].split('/')[0])
    connection = http.client.HTTPConnection('127.0.0.1', port, timeout=10)

    def call(method, path, body=None, kind='application/json', say=''):
        print(f'{method} {path} {body if body and not say else ""}{say}'.rstrip())
        connection.request(method, path, body, {'Content-Type': kind} if body else {})
        answer = connection.getresponse()
        print(f'  {answer.status} {answer.read().decode()}'.rstrip())

    call('GET', '/rooms')
    call('POST', '/rooms', '{"name": "bath", "wanted": 23}')
    call('PUT', '/rooms/0', '{"name": "kitchen", "wanted": 18.5}')
    call('POST', '/readings',
         '{"list": [{"room": 0, "celsius": 20}, {"room": 1, "celsius": 17.5}]}')
    call('GET', '/rooms')
    call('GET', '/rooms/7')
    print()
    call('PUT', '/rooms/0', '{"name": "kitchen", "wanted": "18.5"}')
    call('PUT', '/rooms/0', '{"name": "kitchen", "wanted": 18.5, "measured": 99}')
    call('PUT', '/rooms/0', '{"name": "kitchen"}')
    call('PUT', '/rooms/0', '{"name": "the room under the stairs", "wanted": 18.5}')
    call('PUT', '/rooms/0', '{"name": "kitchen"')
    call('PUT', '/rooms/0', '{"name": "kitchen", "wanted": 95}')
    call('PUT', '/rooms/0', '{"name": "kitchen", "wanted": 18.5}', 'text/plain',
         '(the same as text/plain)')
    call('PUT', '/rooms/0', '{"name": "kitchen", "wanted": 18.5' + ' ' * 500 + '}',
         say='(a body of 535 bytes)')
finally:
    server.kill()
    server.wait()
