"""Starts http_bill (the command given) and asks for the bill, with its length and its text."""
import http.client
import subprocess
import sys

server = subprocess.Popen(sys.argv[1:] + ['0'], stdout=subprocess.PIPE, text=True)
try:
    port = int(server.stdout.readline().split(':')[2].split('/')[0])
    connection = http.client.HTTPConnection('127.0.0.1', port, timeout=20)
    print('GET /')
    connection.request('GET', '/')
    answer = connection.getresponse()
    print(f'  {answer.status}, Content-Length: {answer.getheader("content-length")}')
    for line in answer.read().decode().splitlines():
        print('  ' + line)
finally:
    server.kill()
    server.wait()
