#!/usr/bin/env python3
"""Interoperability of the HTTP server (on io_uring sockets) with independent clients:
curl, Python's http.client, and a raw socket for pipelining and malformed requests."""
import http.client
import socket
import subprocess
import sys

exe = sys.argv[1]
srv = subprocess.Popen([exe], stdout=subprocess.PIPE, text=True)
try:
    port = int(srv.stdout.readline())
    base = 'http://127.0.0.1:%d' % port

    out = subprocess.run(['curl', '-sS', '--max-time', '5', base + '/curl'], capture_output=True,
                         text=True, check=True).stdout
    assert out == 'hello from vtr: GET /curl body 0\n', out
    # curl: chunked upload, several requests on one connection, HEAD.
    out = subprocess.run(['curl', '-sS', '--max-time', '5', '-H', 'Transfer-Encoding: chunked',
                          '--data-binary', 'abcdef', base + '/up'], capture_output=True, text=True,
                         check=True).stdout
    assert out == 'hello from vtr: POST /up body 6\n', out
    v = subprocess.run(['curl', '-sS', '-v', '--max-time', '5', base + '/a', base + '/b'],
                       capture_output=True, text=True, check=True)
    assert 'Re-using existing connection' in v.stderr or 'Reusing existing' in v.stderr, v.stderr
    h = subprocess.run(['curl', '-sS', '-I', '--max-time', '5', base + '/h'], capture_output=True,
                       text=True, check=True).stdout
    assert h.startswith('HTTP/1.1 200 OK') and 'Content-Length: 31' in h, h

    # Python http.client, keep-alive with a body.
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
    for i in range(3):
        c.request('POST', '/py%d' % i, body=b'x' * (100 * i))
        r = c.getresponse()
        body = r.read().decode()
        assert r.status == 200 and body == 'hello from vtr: POST /py%d body %d\n' % (i, 100 * i), body
    c.close()

    # Raw: pipelining and a smuggling attempt.
    s = socket.create_connection(('127.0.0.1', port), timeout=5)
    s.sendall(b'GET /p1 HTTP/1.1\r\nHost: x\r\n\r\nGET /p2 HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n')
    data = b''
    while True:
        chunk = s.recv(4096)
        if not chunk:
            break
        data += chunk
    assert data.count(b'HTTP/1.1 200 OK') == 2 and b'/p2' in data, data
    s = socket.create_connection(('127.0.0.1', port), timeout=5)
    s.sendall(b'POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n')
    data = s.recv(4096)
    assert data.startswith(b'HTTP/1.1 400'), data
    print('http interop ok')
finally:
    srv.terminate()
    srv.wait()
