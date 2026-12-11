#!/usr/bin/env python3
"""Interoperability of the pipelined HTTP/1.1 client (on io_uring sockets) with independent
servers: Python's http.server (HTTP/1.1, keep-alive, files) and the vtr server, nginx too
when it is installed. Each server answers COUNT requests made by WORKERS coroutines on one
connection; every response must belong to its own request (the path is in the body).

Usage: pipeline_interop_test.py CLIENT HELLO_SERVER. Exits 77 (skipped) when no server
other than vtr's own can run here."""
import functools
import http.server
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

client, hello = sys.argv[1], sys.argv[2]
COUNT, WORKERS = 60, 8


def run_client(port, expect):
    p = subprocess.run([client, str(port), str(COUNT), str(WORKERS)], capture_output=True,
                       text=True, timeout=30)
    assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)
    seen = {}
    for line in p.stdout.splitlines():
        i, method, status, *body = line.split(' ', 3)
        seen[int(i)] = (method, int(status), body[0] if body else '')
    assert sorted(seen) == list(range(COUNT)), sorted(seen)
    for i, (method, status, body) in seen.items():
        assert status == 200, (i, status)
        want = '' if method == 'HEAD' else expect(i)
        assert body == want, (i, method, body, want)
    return p.stderr.strip()


class Quiet(http.server.SimpleHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'  # keep-alive, so the requests share one connection

    def log_message(self, *args):
        pass


ran = []
root = tempfile.mkdtemp()
try:
    for i in range(COUNT):
        with open(os.path.join(root, str(i)), 'w') as f:
            f.write('file %d\n' % i)

    # Python's http.server: one thread per connection, requests read from a buffered file,
    # so pipelined requests are answered in order.
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0),
                                          functools.partial(Quiet, directory=root))
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    try:
        stats = run_client(srv.server_address[1], lambda i: 'file %d|' % i)
        ran.append('python http.server (%s)' % stats)
    finally:
        srv.shutdown()

    # nginx, when installed (it is not on the development machine, so this part is
    # unexercised there): the same files on a fixed loopback port, from a temp prefix.
    nginx = shutil.which('nginx')
    if nginx:
        conf = os.path.join(root, 'nginx.conf')
        with open(conf, 'w') as f:
            f.write('daemon off; pid %s/nginx.pid; error_log stderr;\n'
                    'events {}\nhttp { access_log off; server { listen 127.0.0.1:18089;'
                    ' root %s; } }\n' % (root, root))
        ng = subprocess.Popen([nginx, '-p', root, '-c', conf], stderr=subprocess.DEVNULL)
        try:
            time.sleep(0.5)
            stats = run_client(18089, lambda i: 'file %d|' % i)
            ran.append('nginx (%s)' % stats)
        finally:
            ng.terminate()
            ng.wait()

    # The vtr server over io_uring (it batches pipelined responses).
    vs = subprocess.Popen([hello], stdout=subprocess.PIPE, text=True)
    try:
        port = int(vs.stdout.readline())
        stats = run_client(port, lambda i: 'hello from vtr: GET /%d body 0|' % i)
        ran.append('vtr http_hello (%s)' % stats)
    finally:
        vs.terminate()
        vs.wait()
finally:
    shutil.rmtree(root, ignore_errors=True)

print('pipeline interop ok:', '; '.join(ran))
if not any(r.startswith(('python', 'nginx')) for r in ran):
    sys.exit(77)
